using Avalonia.Platform.Storage;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed partial class ProjectStart
{
    internal HealthView? View {get;private set;}
    internal Button OpenButton {get;private set;}=null!;
    internal Button UpgradeButton {get;private set;}=null!;
    internal Button ApplyUpgrade {get;private set;}=null!;
    internal UpgradePlan? PendingPlan {get;private set;}
    internal TextBox CopyPath {get;}=Entry(hint:"New destination outside the original and the kit");
    internal UpgradeResult? Receipt {get;private set;}
    private Control? upgradeView;

    internal async Task Inspect(string path,CancellationToken cancel)
    {
        Message("Reading recognized metadata without loading code…");
        var report=await Task.Run(()=>ProjectHealth.Read(path,request.Profile,cancel),cancel);
        cancel.ThrowIfCancellationRequested();
        Review(report);
    }
    private void Review(HealthReport report)
    {
        Report=report;
        PendingPlan=null;
        Title="Cosmic Studio  ·  Read-only inspection";
        var location=new SelectableTextBlock{Text=report.Root,FontSize=13,Foreground=Muted,TextTrimming=TextTrimming.CharacterEllipsis};
        location.Hint(report.Root);
        var title=Column(Across("*,Auto",Label(report.Name,22,Fore,true),
            Surface(Label("READ ONLY",12,Fore,true),Group,7,3)),location);
        title.Margin=new(0,0,0,17);
        View=new(report);
        OpenButton=Primary(request.Safe ? "Open in safe mode" : "Open trusted project",()=>_=TaskFor(t=>Open(report,request.Safe,t)));
        var repair=ActionButton("Safe mode",()=>_=TaskFor(t=>Open(report,true,t)),
            "Load recognized data with game compilation and optional tools disabled.");
        repair.IsVisible=!request.Safe;
        // A missing package may need repair in Safe mode. Still require the
        // engine, manifest and data readers to match before creating a session.
        bool compatible=report.Operations.Any(x=>x.Operation=="edit" && x.CanOpen);
        OpenButton.IsEnabled=request.Safe ? compatible : report.Ready;
        repair.IsEnabled=compatible;
        UpgradeButton=ActionButton("Plan upgrade copy…",()=>ChooseCopy(report));
        UpgradeButton.IsVisible=report.CanUpgrade;
        var editable=ActionButton("Make assets editable…",()=>ChooseLibrary(report),
            "Create a separate project with editable models and materials. The original assets stay intact.");
        editable.IsVisible=report.Content is "catalog" or "character" && report.Project!=null;
        var refresh=ActionButton("Inspect again",()=>_=TaskFor(t=>Inspect(report.Root,t)));
        var actions=new WrapPanel();
        foreach (var b in new[]{OpenButton,repair,editable,UpgradeButton,refresh}) {b.Margin=new(0,6,9,0);actions.Children.Add(b);}
        var bottom=Column(Paragraph("Opening a trusted project can run its C# code and build steps. Inspect unfamiliar files first. Editor extensions require separate approval."),
            actions);
        bottom.Margin=new(0,16,0,0);
        page.Child=Down("Auto,*,Auto",title,View.Root,bottom);
        Message(report.Ready ? "Read-only inspection complete. No project code ran." :
            report.CanUpgrade ? "Review compatibility and choose a separate copy." :
            "Opening is restricted. Review Overview and Issues.");
    }

    private async Task Open(HealthReport reviewed,bool safe,CancellationToken token)
    {
        Message("Checking project identity and opening…");
        var settings=await Task.Run(()=>
        {
            var fresh=ProjectHealth.Read(reviewed.Root,request.Profile,token);
            if (fresh.Project!=reviewed.Project || fresh.Pin!=reviewed.Pin || fresh.Name!=reviewed.Name ||
                fresh.Api!=reviewed.Api || fresh.Installation!=reviewed.Installation ||
                !(safe ? fresh.Operations.First().CanOpen : fresh.Ready))
                throw new InvalidOperationException("The selected game changed or requires review. Inspect it again.");
            return request.Resolve(fresh,safe);
        },token);
        token.ThrowIfCancellationRequested();
        cancel.IsEnabled=false;
        launch(settings);
        launched=true;
        Remember(reviewed);
    }

    private void ChooseLibrary(HealthReport report)
    {
        Title="Cosmic Studio  ·  Editable assets";
        var target=Entry(report.Root+" - Editable","New project folder");
        var browse=ActionButton("Browse…",()=>_=TaskFor(async token=>
        {
            var folders=await StorageProvider.OpenFolderPickerAsync(new(){Title="Choose a parent for the editable project"});
            if (folders.FirstOrDefault()?.TryGetLocalPath() is {} dir && !token.IsCancellationRequested)
                target.Text=Path.Combine(dir,Path.GetFileName(report.Root)+" - Editable");
        }));
        browse.Margin=new(8,0,0,0);
        bool character=report.Content=="character";
        var original=Entry(hint:"Original glTF or GLB");
        var scene=Entry(hint:"Optional scene index");
        var chooseArt=ActionButton("Browse…",()=>_=TaskFor(async token=>
        {
            var files=await StorageProvider.OpenFilePickerAsync(new()
            {
                Title="Choose the original character model",AllowMultiple=false,
                FileTypeFilter=[new FilePickerFileType("glTF or GLB"){Patterns=["*.gltf","*.glb"]}]
            });
            if (files.FirstOrDefault()?.TryGetLocalPath() is {} file && !token.IsCancellationRequested)
                original.Text=file;
        }));
        chooseArt.Margin=new(8,0,0,0);
        var sources=Column(Label("Original character model",14,Fore,true),
            Across("*,Auto",original,chooseArt),scene,
            Paragraph("Keep external buffers and textures beside the model in their original locations. "+
                "Leave the scene index empty to use the default scene."));
        sources.IsVisible=character;
        var review=Primary("Review copy",()=>_=TaskFor(t=>ReviewLibrary(report,target.Text ?? "",
            original.Text ?? "",scene.Text ?? "",t)));
        var view=Column(Label(character ? "Recover editable character assets" : "Convert a catalog to editable assets",22,Fore,true),
            Paragraph("Studio will create a separate project with glTF source files, textures and an editable library. "+
                "The project ID, scene, scripts and engine association are preserved."),
            sources,Label("Destination folder",14,Fore,true),Across("*,Auto",target,browse),
            Row(review,ActionButton("Back",()=>Review(report))));
        view.Spacing=16;
        page.Child=Scroll(view);
        Message("No project code will run. You can review the files before creating the copy.");
    }

    internal sealed record EditableReview(string Destination,long Bytes,string SourceDirectory,
        string Description,string[] Retained,string Fingerprint,Func<CancellationToken,Task<string>> Publish);

    internal static EditableReview PrepareEditable(HealthReport report,string destination,
                                                  string original,string sceneText,CancellationToken cancel)
    {
        void Verify(Guid id,string name)
        {
            if (id.ToString()!=report.Project || name!=report.Name)
                throw new InvalidOperationException("The selected game changed. Inspect it again.");
        }
        if (report.Content=="character")
        {
            if (string.IsNullOrWhiteSpace(original))
                throw new ArgumentException("Choose the original glTF or GLB for this character.");
            uint? scene=null;
            if (!string.IsNullOrWhiteSpace(sceneText))
            {
                if (!uint.TryParse(sceneText.Trim(),System.Globalization.NumberStyles.None,
                    System.Globalization.CultureInfo.InvariantCulture,out uint index))
                    throw new ArgumentException("Use a nonnegative scene index or leave it empty.");
                scene=index;
            }
            var actor=CharacterCopy.Plan(report.Root,destination.Trim(),original.Trim(),scene,cancel);
            Verify(actor.ProjectId,actor.Name);
            return new(actor.Destination,actor.CopyBytes,actor.SourceDirectory,
                $"Rebuild the character from {actor.OriginalArt} (scene {actor.Scene?.ToString() ?? "default"}). "+
                "The cooked pair stays in the original project.",actor.RetainedAtSource,actor.SourceDigest,
                token=>CharacterCopy.Publish(actor.Source,actor.Destination,actor.OriginalArt,actor.Scene,actor.Id,token));
        }
        var plan=CatalogCopy.Plan(report.Root,destination.Trim(),cancel);
        Verify(plan.ProjectId,plan.Name);
        return new(plan.Destination,plan.CopyBytes,plan.SourceDirectory,
            "Keep the original catalog for reference. Use Assets/Game.library.json for editing.",
            plan.RetainedAtSource,plan.SourceDigest,token=>CatalogCopy.Publish(plan.Source,plan.Destination,plan.Id,token));
    }

    private async Task ReviewLibrary(HealthReport report,string destination,string original,string sceneText,CancellationToken cancel)
    {
        var plan=await Task.Run(()=>PrepareEditable(report,destination,original,sceneText,cancel),cancel);
        cancel.ThrowIfCancellationRequested();
        var create=Primary("Create editable copy",()=>_=TaskFor(async token=>
        {
            Message("Generating assets and checking scenes and prefabs…");
            string copy=await Task.Run(()=>plan.Publish(token),token);
            await Inspect(copy,CancellationToken.None);
            Message("Editable copy created. Review its project health before opening.");
        }));
        var view=Column(Label("Review editable copy",22,Fore,true),
            Paragraph(report.Root+"   →   "+plan.Destination,Fore),
            Paragraph($"Project input size {plan.Bytes:N0} bytes. Generate sources in Assets/{plan.SourceDirectory}."),
            Paragraph(plan.Description),
            Paragraph("Local data left at source    "+(plan.Retained.Length==0 ? "None" : string.Join(", ",plan.Retained))),
            Paragraph("Source fingerprint    "+plan.Fingerprint),
            Paragraph("This checks asset bindings without compiling or running the game."),
            Row(ActionButton("Cancel",()=>Review(report)),create));
        view.Spacing=12;
        page.Child=Scroll(view);
        Message("The original project and its saves stay in place.");
    }

    private void ChooseCopy(HealthReport report)
    {
        if (!report.CanUpgrade) throw new InvalidOperationException("This project has no supported copy upgrade.");
        PendingPlan=null;
        Title="Cosmic Studio  ·  Upgrade copy";
        CopyPath.Text=report.Root+" - Upgraded";
        if (upgradeView==null)
        {
            var plan=Primary("Review plan",()=>_=TaskFor(t=>Plan(CopyPath.Text ?? "",t)));
            var repair=ActionButton("Review repair copy",()=>_=TaskFor(t=>Plan(CopyPath.Text ?? "",t,true)));
            var change=ActionButton("Browse…",()=>_=TaskFor(async token=>
            {
                var folders=await StorageProvider.OpenFolderPickerAsync(new(){Title="Choose a parent for the upgraded copy"});
                if (folders.FirstOrDefault()?.TryGetLocalPath() is {} dir && !token.IsCancellationRequested)
                    CopyPath.Text=Path.Combine(dir,Path.GetFileName(Report!.Root)+" - Upgraded");
            }));
            change.Margin=new(8,0,0,0);
            var view=Column(Label("Upgrade a separate copy",23,Fore,true),
                Paragraph("Choose a fresh location. Studio will estimate peak storage and check the source and selected installation before you authorize any code execution."),
                Label("Destination folder",14,Fore,true),Across("*,Auto",CopyPath,change),
                Paragraph("Choose a repair copy for a draft that cannot build or export yet. Studio will check its files without executing the project."),
                Row(plan,repair,ActionButton("Back",()=>Review(Report!))));
            view.Spacing=16;
            upgradeView=Scroll(view);
        }
        page.Child=upgradeView;
        Message("The original, its association, saves and exports will stay in place.");
    }
    internal async Task Plan(string destination,CancellationToken cancel,bool repair=false)
    {
        var report=Report!;
        Message("Hashing the source and this installation…");
        var p=await Task.Run(()=>CopyUpgrade.Plan(report.Root,GameWorkspace.RuntimeRoot,destination.Trim(),cancel,repair),cancel);
        cancel.ThrowIfCancellationRequested();
        if (p.ProjectId.ToString()!=report.Project || p.ContentId!=report.Installation)
            throw new InvalidOperationException("Identity changed. Inspect the project again.");
        PendingPlan=p;
        var scope=Column(Label(repair ? "Review repair copy" : "Review upgrade",22,Fore,true),
            Paragraph(p.Source+"   →   "+p.Destination,Fore),
            Paragraph($"{p.Entries:N0} entries    ·    {p.CopyBytes:N0} bytes copied    ·    {p.EstimatedPeakBytes:N0} peak bytes required"),
            Paragraph("Target engine "+p.Version+"    "+p.ContentId),
            Paragraph("Plan "+p.Id),
            Paragraph("Retained at source    "+(p.RetainedAtSource.Length==0 ? "No local data found" : string.Join(", ",p.RetainedAtSource))),
            Label("Changes",14,Fore,true),Paragraph(string.Join("\n",p.Changes)),
            Label("Validation",14,Fore,true),Paragraph(string.Join("\n",p.Validation)),
            Label("Separate checks",14,Fore,true),Paragraph(string.Join("\n",p.SeparateChecks)));
        scope.Spacing=9;
        var back=ActionButton("Cancel plan",()=>Review(report));
        ApplyUpgrade=Primary(repair ? "Create repair copy" : "Trust and validate copy",()=>_=TaskFor(t=>Execute(p,t)));
        var footer=Column(Paragraph(repair ? "Incomplete copy for editing. No compilation or export checks will run." :
            "Runs the copy’s project build and verification code. Continue only if you trust these sources.",Warn),Row(back,ApplyUpgrade));
        footer.Margin=new(0,12,0,0);
        page.Child=Down("*,Auto",Scroll(scope),footer);
        Message("No changes yet. This plan applies to the inspected bytes only.");
    }

    internal async Task Execute(UpgradePlan plan,CancellationToken token)
    {
        if (PendingPlan!=plan) throw new InvalidOperationException("Review the current upgrade plan first.");
        Message(plan.RequiresTrustedProject ? "Rechecking files, compiling in private storage and verifying a standalone game…" :
            "Checking metadata and preparing an incomplete repair copy…");
        Receipt=await Task.Run(()=>UpgradeClient.Execute(plan,token),token);
        await Inspect(Receipt.Destination,CancellationToken.None);
        Message(Receipt.RepairOnly ? "Repair copy created. Open in safe mode and fix outstanding issues before export. Evidence in "+Receipt.Evidence :
            "Copy verified and published. Open it separately to test Play. Evidence in "+Receipt.Evidence);
    }
}
