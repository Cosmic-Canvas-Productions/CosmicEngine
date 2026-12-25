using Cosmic.Studio;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int LightingCheck(string project,string output,string expected)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh lighting check folder.");
        Directory.CreateDirectory(output);
        return Program.Launch(["--project",project,"--trust-project","--raster","--cache",
            Path.Combine(output,"Cache"),"--check",Path.Combine(output,"Checks")],async host=>
        {
            var s=host.Session;
            Require(s.Ready,"Studio did not load the lighting fixture.");
            foreach (bool indexed in new[]{ false,true })
            {
                var plan=await host.ReviewExport(null,indexed,s.Token);
                Require(plan.Problem==null,$"Review failed for {expected}, indexed={indexed}. {plan.Problem}");
            }
            async Task CheckView()
            {
                var scene=host.Scene;
                await Until(()=>scene.Failed || scene.Shown.Stamp==s.Project.State.Revision,
                    "The lighting check did not reach the edited scene.");
                Require(!scene.Failed && !scene.LightBudgetExceeded,"Unexpected light budget warning.");
            }
            host.Dock.Show("scene");
            if (expected=="PageBoundary")
            {
                await CheckView();
                s.Tools.Delete(s.Tools.Status().Revision,"2");
                s.Refresh();
                await CheckView();
                var plan=await host.ReviewExport(null,false,s.Token);
                Require(plan.Problem==null,"A light removal invalidated the build. "+plan.Problem);
                s.Tools.Undo(s.Tools.Status().Revision);
                s.Refresh();
                await CheckView();
            }
            else await CheckView();
            Console.WriteLine($"Studio light review passed for {expected}.");
        });
    }
}
