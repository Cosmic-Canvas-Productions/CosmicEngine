using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

internal sealed record UpgradePlan(int Protocol,string Source,string Destination,Guid ProjectId,string Name,
    string SourceDigest,string Kit,string ContentId,string? DescriptorHash,string Version,string OldApi,
    string NewApi,int Entries,long CopyBytes,long EstimatedPeakBytes,string[] RetainedAtSource,
    string[] Changes,string[] Validation,string[] SeparateChecks,bool RequiresTrustedProject,
    string? OldUi,string? NewUi)
{
    internal string Id=>Digest(this);
}

internal sealed record UpgradeResult(string Destination,Guid ProjectId,string PlanId,string ContentId,string Evidence,
    int Prefabs,int Levels,string? VerifiedExport,string? Scripts,bool RepairOnly=false);

internal static class CopyUpgrade
{
    private static bool Within(string root,string path)
    {
        string relative=Path.GetRelativePath(root,path);
        return !Path.IsPathRooted(relative) && relative!=".." &&
            !relative.StartsWith(".."+Path.DirectorySeparatorChar,StringComparison.Ordinal);
    }

    internal static string NewDestination(string input,string source,string kit)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(input);
        string destination=Path.TrimEndingDirectorySeparator(Path.GetFullPath(input));
        var parent=Path.GetDirectoryName(destination) ?? throw new IOException("Choose a fresh project folder");
        DirectoryPath(parent);
        string leaf=Path.GetFileName(destination);
        Require(LocalName(leaf) && !leaf.StartsWith(".cosmic-",StringComparison.OrdinalIgnoreCase) &&
            !Within(source,destination) && !Within(destination,source) && !Within(kit,destination) &&
            !Within(destination,kit),"Choose a separate project folder outside the source and installation");
        Require(!Exists(destination),"The upgrade destination already exists");
        return destination;
    }

    private sealed record Prepared(UpgradePlan Plan,ProjectInspection Project,ProjectInventory Files,EngineInstallation Kit);
    private static Prepared Prepare(string source,string kitRoot,string destination,CancellationToken cancel,bool repair)
    {
        var project=ProjectInspection.Inspect(source);
        string kitPath=DirectoryPath(kitRoot);
        string target=NewDestination(destination,project.Root,kitPath);
        var kit=EngineInstallation.ReadKit(kitPath);
        var check=Compatibility.Check(project,kit,"edit");
        if (!(check.MayUpgrade || repair && check.CanOpen && kit.Supports("copy-upgrade")) || kit.Engine==null)
            throw new InvalidDataException("A verified upgrade path is unavailable. "+check.Reason);
        var inventory=new ProjectInventory(project.Root,cancel);
        long peak=repair ? checked(inventory.Total+kit.Bytes+(1L<<20)) : checked(3*inventory.Total+kit.Bytes+(512L<<20));
        List<string> changes=["Copy authored and unrecognized project files, retaining the project GUID",
            "Replace API/Cosmic.dll in the copy and associate Game.cosmicversion with the selected kit",
            "Keep project, scene, script and asset formats unchanged. No save files are converted"];
        if (project.UiHash!=null)
        {
            Require(kit.UiHash!=null,"The target installation has no matching UI API");
            changes.Add($"Replace API/Cosmic.UI.dll in the copy ({project.UiHash} to {kit.UiHash})");
        }
        if (repair) changes.Add("Create an incomplete repair copy. No project code will run and no export will be certified");
        var plan=new UpgradePlan(1,project.Root,target,project.Id,project.Name,inventory.Fingerprint,
            kitPath,kit.ContentId,kit.DescriptorHash,kit.Engine.Version,project.ApiHash,kit.ApiHash,
            inventory.Entries.Length,inventory.Total,peak,inventory.Retained,
            changes.ToArray(),
            repair ? ["Recheck both fingerprints","Inspect metadata, API and project identity","Compare unchanged inputs"] :
            ["Recheck both fingerprints","Decode project and prefabs","Compile saved scripts and verify a private export",
             "Compare unchanged inputs and publish to a fresh folder"],
            repair ? ["Open safely and repair the copied project","Compile and verify a new export before distribution"] :
            ["Open in Studio and play","Exercise GPU rendering, replays and saves in a private profile","Accept the new Hub association"],
            !repair,project.UiHash,project.UiHash==null ? null : kit.UiHash);
        return new(plan,project,inventory,kit);
    }

    internal static UpgradePlan Plan(string source,string kit,string destination,CancellationToken cancel,bool repair=false)=>
        Prepare(source,kit,destination,cancel,repair).Plan;

    internal static async Task<UpgradeResult> Execute(string source,string kit,string destination,string confirmation,
        CancellationToken cancel,bool repair=false)
    {
        Require(IsDigest(confirmation),"Supply the exact reviewed plan ID");
        var review=Prepare(source,kit,destination,cancel,repair);
        cancel.ThrowIfCancellationRequested();
        var plan=review.Plan;
        Require(plan.Id==confirmation,"Stale upgrade plan. Review the current project, destination and engine again");
        Require(Paths.Equals(DirectoryPath(GameWorkspace.RuntimeRoot),plan.Kit) &&
            Paths.Equals(DirectoryPath(AppContext.BaseDirectory),DirectoryPath(Path.Combine(plan.Kit,EngineInstallation.ToolsPath))),
            "Launch Cosmic.Tools from the reviewed target installation to validate this copy");
        var drive=new DriveInfo(Path.GetPathRoot(plan.Destination)!);
        Require(drive.AvailableFreeSpace>=plan.EstimatedPeakBytes,"Insufficient space for the estimated upgrade and validation work");
        var parent=Path.GetDirectoryName(plan.Destination)!;
        string work=Path.Combine(parent,".cosmic-upgrade-"+Guid.NewGuid().ToString("N"));
        string candidate=Path.Combine(work,"Project");
        Require(!Exists(work),"Upgrade working directory already exists");
        Directory.CreateDirectory(work);
        try
        {
            WriteNew(Path.Combine(work,"Plan.json"),new { planId=confirmation,plan });
            review.Files.CopyTo(candidate,cancel);
            string api=Path.Combine(candidate,"API","Cosmic.dll");
            File.Copy(Path.Combine(plan.Kit,EngineInstallation.ApiPath),api,false);
            if (plan.NewUi!=null)
                File.Copy(Path.Combine(plan.Kit,EngineInstallation.UiPath),Path.Combine(candidate,"API","Cosmic.UI.dll"),false);
            var pin=ProjectVersion.Pin(review.Project,review.Kit);
            WriteNew(Path.Combine(candidate,ProjectVersion.FileName),pin);
            var copy=new ProjectInventory(candidate,cancel);
            review.Files.VerifyUnchanged(copy);
            var project=ProjectInspection.Inspect(candidate);
            Require(project.Id==plan.ProjectId && project.Name==plan.Name && project.UiHash==plan.NewUi &&
                Compatibility.Check(project,review.Kit,"edit").Status=="exact","Converted copy failed the pinned project check");
            string? verified=null,scripts=null;
            if (!repair)
            {
                var workspace=GameWorkspace.OpenForUse(candidate);
                if (project.Prefabs!=0)
                {
                    var index=await workspace.ListPrefabs(cancel);
                    Require(index.Names.Length==project.Prefabs,"The prefab inventory changed");
                    foreach (string name in index.Names) await workspace.InspectPrefab(name,cancel:cancel);
                }
                var result=await GameWorkspace.ExportSaved(candidate,Path.Combine(work,"Validation"),cancel);
                verified=result.Manifest;
                scripts=result.Scripts;
            }
            var validated=new ProjectInventory(candidate,cancel);
            Require(copy.Entries.SequenceEqual(validated.Entries) &&
                validated.Retained.All(name=>name is "bin" or "obj" or "Library"),
                "Project files changed during validation");
            var final=Prepare(plan.Source,plan.Kit,plan.Destination,cancel,repair);
            Require(final.Plan.Id==confirmation,"Source or kit changed during validation. Review a new plan");
            var receipt=new UpgradeResult(plan.Destination,plan.ProjectId,confirmation,plan.ContentId,work,
                project.Prefabs,project.Levels,verified,scripts,repair);
            WriteNew(Path.Combine(work,repair ? "Repair.json" : "Validated.json"),receipt);
            cancel.ThrowIfCancellationRequested();
            DirectoryPath(parent);
            DirectoryPath(candidate);
            Directory.Move(candidate,plan.Destination);
            return receipt;
        }
        catch (Exception ex)
        {
            var message=ex is OperationCanceledException ? "Upgrade cancelled" : ex.Message;
            try { WriteNew(Path.Combine(work,"Failure.json"),new { message }); }
            catch (Exception logError) when (logError is IOException or UnauthorizedAccessException) { }
            throw new IOException($"{message}. Inspect the private upgrade attempt at {work}",ex);
        }
    }
}
