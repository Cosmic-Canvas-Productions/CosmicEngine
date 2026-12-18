using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int CopyUpgradeUI(string source,string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh upgrade output.");
        var kit=EngineInstallation.ReadKit(GameWorkspace.RuntimeRoot);
        string before=ProjectProof(source);
        var original=ProjectInspection.Inspect(source);
        Require(kit.Status=="verified" && original.Version!.PreferredEngine.ContentId!=kit.ContentId,"Expected another exact kit.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        string target=At("Vintage II");
        string? published=null;
        int result=Program.Start(["--inspect",source,"--profile",At("Private"),"--no-user-packages","--validation","--raster"],async start=>
        {
            void Untouched()
            {
                Require(ProjectProof(source)==before,"The source changed.");
                Require(!Path.Exists(target),"Published unapproved copy.");
            }
            Button Action(string caption)=>start.Shell.GetVisualDescendants().OfType<Button>().Single(x=>x.Content is string title && title==caption);
            async Task<UpgradePlan> Plan()
            {
                PressButton(start.UpgradeButton);
                start.CopyPath.Text=target;
                await Flush();
                PressButton(Action("Review plan"));
                await Until(()=>!start.Busy,"No upgrade plan.",90);
                var p=start.PendingPlan ?? throw new Exception(start.Error ?? "Expected a plan.");
                Require(p.ProjectId==original.Id && p.ContentId==kit.ContentId && p.Destination==target &&
                    p.OldApi==original.ApiHash && p.NewApi==kit.ApiHash && p.OldApi!=p.NewApi && p.RequiresTrustedProject,
                    "Unexpected upgrade scope.");
                Untouched();
                return p;
            }
            await Flush();
            Require(start.Report is {Ready:false,CanUpgrade:true} && !start.OpenButton.IsEnabled &&
                start.Report.Operations.Single(x=>x.Operation=="edit").Status=="migration-required","Expected inspection only.");
            StudioWindow.Capture(start.Shell,At("Review.png"));
            var p=await Plan();
            await Flush();
            StudioWindow.Capture(start.Shell,At("Plan.png"));
            PressButton(Action("Cancel plan"));
            Require(start.PendingPlan==null && start.Receipt==null && !Directory.EnumerateDirectories(output,".cosmic-upgrade-*").Any(),
                "Discarded plan executed.");
            Untouched();
            try
            {
                await Task.Run(()=>UpgradeClient.Execute(p with { Entries=p.Entries+1 },default));
                throw new Exception("Stale confirmation accepted.");
            }
            catch(IOException e) when (e.Message.Contains("Stale upgrade plan")) { File.WriteAllText(At("Stale.txt"),e.Message); }
            Untouched();
            var reviewed=await Plan();
            Require(reviewed.Id==p.Id,"Plan drifted on review.");
            PressButton(start.ApplyUpgrade);
            await Until(()=>!start.Busy || Directory.EnumerateDirectories(output,".cosmic-upgrade-*").Any(),"Validator did not start.");
            Require(start.Busy && start.Receipt==null,start.Error ?? "No cancel opportunity.");
            start.RaiseEvent(new KeyEventArgs{RoutedEvent=InputElement.KeyDownEvent,Source=start,Key=Key.Escape});
            await Until(()=>!start.Busy,"Cancel did not finish.",90);
            Untouched();
            var attempt=Directory.EnumerateDirectories(output,".cosmic-upgrade-*").Single();
            var failure=File.ReadAllText(Path.Combine(attempt,"Failure.json"));
            Require(start.Receipt==null && failure.Contains("cancel",StringComparison.OrdinalIgnoreCase) && !File.Exists(Path.Combine(attempt,"Validated.json")),
                "Missing cancellation evidence. "+failure);
            StudioWindow.Capture(start.Shell,At("Cancelled.png"));
            PressButton(start.ApplyUpgrade);
            await Until(()=>!start.Busy,"Upgrade did not finish.",180);
            var receipt=start.Receipt ?? throw new Exception(start.Error ?? "No receipt.");
            published=receipt.Evidence;
            Require(receipt.ContentId==kit.ContentId && receipt.ProjectId==original.Id && receipt.PlanId==p.Id &&
                File.Exists(Path.Combine(receipt.Evidence,"Validated.json")) && start.Report is {Ready:true} &&
                start.Report.Operations.All(o=>o.CanOpen && o.Status=="exact") && start.Report.Pin==kit.ContentId,"Receipt or copy failed.");
            Require(ProjectProof(source)==before,"Source file or timestamp changed.");
            File.WriteAllText(At("Review.json"),JsonSerializer.Serialize(new{before,planId=p.Id,plan=p,attempt,receipt,start.Report},Json));
            await Flush();
            StudioWindow.Capture(start.Shell,At("Published.png"));
            PressButton(start.OpenButton);
            await Until(()=>!start.Busy,"Could not open published game.");
            if (start.Error!=null) throw new Exception(start.Error);
        },async host=>
        {
            var s=host.Session;
            Require(s.Game?.Root==target && s.Game.Last?.Succeeded==true && s.Ready && !host.Extensions.Trusted,
                "New session did not start with the upgraded project.");
            var next=StartRequest.Next(s.Options with {TrustEditorCode=true,AllowSourceRead=true,Stdio=true,AllowSettings=true},true);
            Require(!next.UseShellExecute && File.Exists(next.FileName) && next.ArgumentList.SequenceEqual(new[]{"--start","--profile",At("Private"),
                "--no-user-packages","--raster","--validation","--safe-mode"}),"New project inherited capabilities.");
            host.Dock.Show("game");
            s.PlayStop();
            await Until(()=>s.Project.State.RunTick>=360 && host.Game.Presentations>10,"No game rendering.");
            s.PauseResume();
            await Flush();
            StudioWindow.Capture(host.Shell,At("Upgraded.png"));
            File.WriteAllText(At("Play.json"),JsonSerializer.Serialize(new {kit.ContentId,before,after=ProjectProof(source),
                published,ticks=s.Project.State.RunTick,host.Game.Presentations,s.ActiveCode},Json));
            s.PlayStop();
        },At("Evidence"));
        Require(result==0 && published!=null && File.Exists(At("Play.json")) && ProjectProof(source)==before &&
            EngineInstallation.ReadKit(GameWorkspace.RuntimeRoot).ContentId==kit.ContentId,"Upgrade test incomplete.");
        Console.WriteLine("Passed installed review, discard, stale plan, interrupted validator, publication, exact pin and Play.");
        return 0;
    }
}
