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
        var refresh=ActionButton("Inspect again",()=>_=TaskFor(t=>Inspect(report.Root,t)));
        var actions=new WrapPanel();
        foreach (var b in new[]{OpenButton,repair,UpgradeButton,refresh}) {b.Margin=new(0,6,9,0);actions.Children.Add(b);}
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

    private void ChooseCopy(HealthReport report)
    {
        if (!report.CanUpgrade) throw new InvalidOperationException("This project has no supported copy upgrade.");
        PendingPlan=null;
        Title="Cosmic Studio  ·  Upgrade copy";
        CopyPath.Text=report.Root+" - Upgraded";
        if (upgradeView==null)
        {
            var plan=Primary("Review plan",()=>_=TaskFor(t=>Plan(CopyPath.Text ?? "",t)));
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
                Row(plan,ActionButton("Back",()=>Review(Report!))));
            view.Spacing=16;
            upgradeView=Scroll(view);
        }
        page.Child=upgradeView;
        Message("The original, its association, saves and exports will stay in place.");
    }
    internal async Task Plan(string destination,CancellationToken cancel)
    {
        var report=Report!;
        Message("Hashing the source and this installation…");
        var p=await Task.Run(()=>CopyUpgrade.Plan(report.Root,GameWorkspace.RuntimeRoot,destination.Trim(),cancel),cancel);
        cancel.ThrowIfCancellationRequested();
        if (p.ProjectId.ToString()!=report.Project || p.ContentId!=report.Installation)
            throw new InvalidOperationException("Identity changed. Inspect the project again.");
        PendingPlan=p;
        var scope=Column(Label("Review upgrade",22,Fore,true),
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
        ApplyUpgrade=Primary("Trust and validate copy",()=>_=TaskFor(t=>Execute(p,t)));
        var footer=Column(Paragraph("Runs the copy’s project build and verification code. Continue only if you trust these sources.",Warn),Row(back,ApplyUpgrade));
        footer.Margin=new(0,12,0,0);
        page.Child=Down("*,Auto",Scroll(scope),footer);
        Message("No changes yet. This plan applies to the inspected bytes only.");
    }

    internal async Task Execute(UpgradePlan plan,CancellationToken token)
    {
        if (PendingPlan!=plan) throw new InvalidOperationException("Review the current upgrade plan first.");
        Message("Rechecking files, compiling in private storage and verifying a standalone game…");
        Receipt=await Task.Run(()=>UpgradeClient.Execute(plan,token),token);
        await Inspect(Receipt.Destination,CancellationToken.None);
        Message("Copy verified and published. Open it separately to test Play. Evidence in "+Receipt.Evidence);
    }
}
